# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Run one external test set. See docs/OTHER_ROUTERS.md for licences and limits."""
import argparse
from collections import Counter
from concurrent.futures import ProcessPoolExecutor, as_completed
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time
import urllib.request
import zipfile

# `python -I` leaves out the script folder. Add it, so that this tool can run isolated.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import tscircuit_bridge  # noqa: E402
import bench as bench_mod  # noqa: E402
import heldout_corpus as heldout_mod  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402


ROOT = Path(__file__).resolve().parents[1]
KICAD = "10.0.9"
# KiCad CLI cuts each list of one violation type at 199 entries. kicad_roundtrip.drc() reports
# a cut list of open connections as "unconnected_truncated".
DRC_TYPE_CAP = rt.DRC_TYPE_CAP
READER = rt.BoardReader(no_swig=True)
PCBNEW_READER = rt.BoardReader(no_swig=False)
# Run a suite script isolated. Its own folder comes last, so it cannot replace a standard module.
ISOLATED = ("import runpy, sys; sys.argv = sys.argv[1:]; sys.path.append(sys.argv.pop(0)); "
            "runpy.run_path(sys.argv[0], run_name='__main__')")
# Keep the D3 preparation scripts at the revision that the KiCad 10 patches target.
SOURCES = {
    "koppar": ("Koppar-AI/autorouter-bench", "ac4b16dadfe6750e19af892acbb10242c1d2c8e9"),
    "corpus": ("punkfab/pcb-corpus", "1e999b4eefd5fdfcc90dc376d2882390245a8e0d"),
    "world": ("LGAI-Research/PCBWorld", "b3d62f5c37e7528670d112e03d9a90029f23f4f3"),
    "pcbench": ("PCBench/PCBench", "dec3be75cbdef74787625f9043c7391cd473bb64"),
}
# The first two sets use different manifests in the same repository.
SETS = {
    "koppar": (8, 1200, ("koppar",)),
    "zap25": (25, 1200, ("koppar",)),
    "pcb-corpus": (235, 600, ("corpus",)),
    "pcbworld": (119, None, ("world", "pcbench", "koppar")),
    "pcbench": (1182, None, ("pcbench",)),
}
_REPO_URL = re.compile(r"https?://(?:github\.com|gitlab\.com)/([A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+)")
_CORPUS_REPO = re.compile(r"^([A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+)@")


def load(path):
    return json.loads(path.read_text(encoding="utf-8"))


def _sha256_file(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def content_digest(hashes):
    """Hash sorted filename-to-digest pairs into one deterministic input digest."""
    payload = json.dumps(sorted(hashes.items()), separators=(",", ":")).encode("utf-8")
    return hashlib.sha256(payload).hexdigest()


def _write_json_atomic(path, payload):
    """Write JSON to a temporary file first, then replace the target path."""
    tmp = path.with_name(path.name + ".tmp")
    tmp.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
    os.replace(tmp, path)


def _valid_segment(value):
    """Return True when value is safe as one directory name on POSIX and Windows."""
    return (isinstance(value, str) and bool(value) and value not in (".", "..")
            and value.strip() == value and not value.endswith(".")
            and not any(ch in value for ch in "/\\:\0"))


def _pcbworld_stem(name):
    """Extract and check the PCBench design name from a PCBWorld board ID."""
    if not isinstance(name, str) or "_" not in name:
        raise ValueError(f"Invalid PCBWorld board name {name!r}")
    prefix, stem = name.split("_", 1)
    if not _valid_segment(prefix) or not _valid_segment(stem):
        raise ValueError(f"Invalid PCBWorld board name {name!r}")
    return stem


def _norm_name(text):
    return re.sub(r"[^a-z0-9]+", "_", (text or "").lower()).strip("_")


def _extract_repos(text):
    """Return sorted lowercase owner/repo identifiers found in a source string."""
    found = set()
    for match in _REPO_URL.findall(text or ""):
        repo = match.rstrip(".,;:)]").removesuffix(".git").lower()
        if "/" in repo:
            found.add(repo)
    corpus_match = _CORPUS_REPO.match((text or "").strip())
    if corpus_match:
        found.add(corpus_match.group(1).removesuffix(".git").lower())
    return sorted(found)


def load_dev_boards(root=ROOT, demo_paths=None):
    """Load public identities for the 29 development boards (8 KiCad demos and 21 KRT)."""
    records = []
    demo_files = {}
    paths = bench_mod.demo_boards() if demo_paths is None else demo_paths
    for path in paths:
        file_path = Path(path)
        if file_path.is_file():
            demo_files[_norm_name(file_path.stem)] = _sha256_file(file_path)
    for rel in bench_mod.DEMOS:
        parts = rel.split("/")
        board = parts[-1]
        names = {_norm_name(part) for part in parts}
        if board.endswith("-unrouted"):
            names.add(_norm_name(board[:-len("-unrouted")]))
        records.append({
            "board": board,
            "suite": "demo",
            "sha256": demo_files.get(_norm_name(board)),
            "repos": [],
            "names": sorted(names),
        })
    provenance = Path(root) / "bench/corpus/krt/PROVENANCE.json"
    if provenance.is_file():
        for item in load(provenance).get("files", []):
            if not item.get("file", "").endswith(".kicad_pcb"):
                continue
            board = Path(item["file"]).stem
            origin = item.get("origin", "")
            names = {_norm_name(board)}
            if "sonde xilinx" in origin.lower():
                names.add("sonde_xilinx")
            records.append({
                "board": board,
                "suite": "krt",
                "sha256": (item.get("sha256") or "").lower() or None,
                "repos": _extract_repos(origin),
                "names": sorted(names),
            })
    return sorted(records, key=lambda rec: (rec["suite"], rec["board"]))


def find_dev_overlaps(entry, dev_boards, *, board_hashes=()):
    """Match one external board row against the 29 development board identities."""
    names = {_norm_name(entry.get("id", ""))}
    if "split" in entry and "_" in entry.get("id", ""):
        names.add(_norm_name(entry["id"].split("_", 1)[1]))
    source = entry.get("source", "")
    if source.lower().endswith(".kicad_pcb"):
        stem = source.replace("\\", "/").rsplit("/", 1)[-1][:-len(".kicad_pcb")]
        names.add(_norm_name(stem))
    names.discard("")
    repos = set(_extract_repos(source)) | set(_extract_repos(entry.get("upstream_source", "")))
    hashes = {h.lower() for h in board_hashes if h}
    matches = []
    for dev in dev_boards:
        reasons = []
        if dev["sha256"] and dev["sha256"] in hashes:
            reasons.append("sha256")
        if repos and repos.intersection(dev["repos"]):
            reasons.append("source_repo")
        if names and names.intersection(dev["names"]):
            reasons.append("board_name")
        if reasons:
            matches.append({"board": dev["board"], "suite": dev["suite"], "matched_by": sorted(reasons)})
    return matches


def sealed_board(source, root=ROOT):
    """Name the held-out board that has this source, or None. Read the list only, never a board.

    The protocol of plan item 134 lets the held-out boards run only for a final decision on a default."""
    repos = set(_extract_repos(source))
    for name in heldout_mod.SEALED_SETS:
        for item in heldout_mod.load_manifest(Path(root) / "bench/corpus" / name)["boards"]:
            origin = item["source"]
            pcbench = origin.get("pcbench_path")
            if (pcbench and source == "PCBench/" + pcbench.rsplit("/", 1)[0]
                    or origin.get("upstream_repo", "").lower() in repos):
                return item["board"]
    return None


def fetch(work, key):
    """Extract files from a pinned GitHub source archive into a fresh directory."""
    repo, rev = SOURCES[key]
    archive = work / (key + ".zip")
    with urllib.request.urlopen(f"https://codeload.github.com/{repo}/zip/{rev}", timeout=300) as src:
        with archive.open("xb") as dst:
            shutil.copyfileobj(src, dst)
    folder = (work / key).resolve()
    folder.mkdir()
    with zipfile.ZipFile(archive) as source:
        for entry in source.infolist():
            root, _, relative = entry.filename.partition("/")
            if root != repo.split("/")[1] + "-" + rev or "\\" in relative or ":" in relative:
                raise ValueError(f"Unexpected archive member {entry.filename}")
            dest = (folder / relative).resolve()
            if entry.is_dir():
                continue
            if folder not in dest.parents or ".." in relative.split("/"):
                raise ValueError(f"Invalid archive path {entry.filename}")
            dest.parent.mkdir(parents=True, exist_ok=True)
            with source.open(entry) as src, dest.open("xb") as dst:
                shutil.copyfileobj(src, dst)


def _pcbench_licence(meta):
    """Read the design license. The MIT license for PCBench covers the dataset code."""
    lic = meta.get("licenses") if isinstance(meta, dict) else None
    if isinstance(lic, dict):
        return lic.get("spdx_id") or lic.get("name") or "unspecified"
    if isinstance(lic, list):
        names = [item.get("name") for item in lic if isinstance(item, dict) and item.get("name")]
        return ", ".join(names) if names else "unspecified"
    if isinstance(lic, str) and lic.strip():
        return lic.strip()
    return "unspecified"


def manifest(work, suite):
    if suite == "pcbworld":
        d3 = load(work / "world/configs/datasets/d3.json")
        rows = []
        for level in ("easy", "medium", "hard"):
            for name in d3[level]["test"]:
                stem = _pcbworld_stem(name)
                rows.append({"id": name, "split": level, "source": "PCBench/PCBs/" + stem,
                             "licence": "Check the original design terms in PCBench"})
        if Counter(r["split"] for r in rows) != {"easy": 99, "medium": 10, "hard": 10}:
            raise ValueError("Unexpected D3 test split")
    elif suite == "pcbench":
        pcbs = work / "pcbench" / "PCBs"
        if not pcbs.is_dir():
            raise FileNotFoundError(f"Missing PCBench PCBs folder at {pcbs}")
        rows = []
        for entry in sorted((p for p in pcbs.iterdir() if p.is_dir()), key=lambda p: p.name):
            meta_path = entry / "metadata.json"
            meta = load(meta_path) if meta_path.is_file() else {}
            row = {
                "id": entry.name,
                "source": "PCBench/PCBs/" + entry.name,
                "licence": _pcbench_licence(meta),
            }
            if isinstance(meta, dict):
                if meta.get("source"):
                    row["upstream_source"] = str(meta["source"])
                if meta.get("layers") is not None:
                    row["layers"] = meta["layers"]
                if meta.get("CAD version"):
                    row["cad_version"] = str(meta["CAD version"])
            rows.append(row)
    elif suite == "pcb-corpus":
        rows = [{"id": b["id"], "source": f"{b['repo']}@{b['commit']}/{b['path']}",
                 "licence": b["licence"], "clean_reference": b["ref_drv"] == 0}
                for b in load(work / "corpus/manifest.json")]
    else:
        name = "manifest.json" if suite == "koppar" else "manifest-zap25.json"
        rows = [{"id": b["name"], "source": b["home"], "licence": b["licence"]}
                for b in load(work / "koppar/boards" / name)["boards"]]
    ids = [r["id"] for r in rows]
    if len(ids) != SETS[suite][0]:
        raise ValueError(f"Missing or extra {suite} board")
    seen_ids = set()
    seen_stems = set()
    for name in ids:
        if not _valid_segment(name):
            raise ValueError(f"Invalid board name {name!r}")
        folded = name.casefold()
        if folded in seen_ids:
            raise ValueError(f"Duplicate or case-colliding {suite} board {name!r}")
        seen_ids.add(folded)
        if suite == "pcbworld":
            stem_folded = _pcbworld_stem(name).casefold()
            if stem_folded in seen_stems:
                raise ValueError(f"Duplicate PCBWorld design {name!r}")
            seen_stems.add(stem_folded)
    for row in rows:
        board = sealed_board(row["source"])
        if board:
            row["sealed"] = board
    return rows


def command(args, **kwargs):
    return rt.run_hidden([str(x) for x in args], check=True, **kwargs)


def check_versions(python):
    checks = {"kicad-cli": ["kicad-cli", "version"]}
    if python:
        checks["pcbnew"] = [python, "-c", "import pcbnew; print(pcbnew.GetBuildVersion())"]
    versions = {}
    for name, cmd in checks.items():
        value = command(cmd, capture_output=True, text=True).stdout.strip()
        # Ubuntu appends the package revision to the Python build string.
        ubuntu = name == "pcbnew" and re.fullmatch(
            re.escape(f"{KICAD}-{KICAD}") + r"~ubuntu[0-9]+(?:\.[0-9]+)+", value)
        if value != KICAD and not ubuntu:
            raise ValueError(f"Expected {name} {KICAD}, got {value!r}")
        versions[name] = value
    return versions


def suite_script(script, *args):
    return [sys.executable, "-I", "-c", ISOLATED, script.parent, script, *args]


def prepare(work, suite, rows, python, jobs=1):
    """Run only the pinned upstream preparation scripts. No engine or policy is needed."""
    if suite in ("pcb-corpus", "pcbench"):
        return
    env = dict(os.environ, KICAD_PYTHON=str(python), PCBNEW_PYTHON=str(python),
               KICAD_CLI=shutil.which("kicad-cli"), PYTHONUTF8="1")
    if suite != "pcbworld":
        env.update(BENCH_WORK=str(work), BOARD_SET="zap25" if suite == "zap25" else "")
        command(suite_script(work / "koppar/scripts/fetch_boards.py"), cwd=work, env=env)
        return

    world = work / "world"
    patches = work / "koppar/pcbworld/patches"
    command(["git", "apply", "--no-index", patches / "drc_fix-kicad10.patch",
             patches / "make_guide-kicad10.patch"], cwd=world)
    prep = world / "tools/datagen/pcbench_prep"
    guide = prep / "make_guide.py"
    # The upstream helper uses a fixed /tmp path. Keep it in this run on Windows too.
    code = guide.read_text(encoding="utf-8")
    helper = "Path('/tmp/_make_guide_refill_helper.py')"
    if code.count(helper) != 1:
        raise ValueError("Unexpected guide helper location")
    guide.write_text(code.replace(helper, "Path(__file__).with_name('_refill.py')"), encoding="utf-8")
    for row in rows:
        if "sealed" in row:
            continue
        name = _pcbworld_stem(row["id"])
        shutil.copytree(work / "pcbench/PCBs" / name, work / "selected" / name)
    env.update(PCBENCH_PCBS_ROOT=str(work / "selected"), PCBENCH_V9_ROOT=str(work / "converted"),
               PCBENCH_NEWDRC_OUT=str(work / "guides"))
    for script in ("convert_v9.py", "drc_fix_v9.py"):
        command(suite_script(prep / script, "--workers", jobs), cwd=work, env=env)
    command(suite_script(guide, "--workers", jobs, "--base-dir", work / "guides",
                         "--stem", "processed_v9", "--suffix", "_guide_v3", "--log", work / "guide.json"),
            cwd=work, env=env)


def stage(work, suite, name, dest):
    """Pair the board and rules under one stem. Never write into the source tree."""
    if suite == "pcbench":
        source = work / "pcbench" / "PCBs" / name / "processed.kicad_pcb"
        if not source.is_file():
            raise FileNotFoundError(f"Missing PCBench processed board for {name}")
        text = source.read_text(encoding="utf-8")
        # Keep the legacy setup and net classes when KiCad 10 reads the board.
        project = heldout_mod.extract_legacy_kicad_project(text, "board.kicad_pro")
        dest.mkdir()
        board = dest / "board.kicad_pcb"
        shutil.copyfile(source, board)
        (dest / "board.kicad_pro").write_text(json.dumps(project, indent=2) + "\n", encoding="utf-8")
        return board
    if suite == "pcb-corpus":
        folder = work / "corpus/boards" / name
        source, rules = folder / "unrouted.kicad_pcb", folder / "board.kicad_pcb"
    elif suite == "pcbworld":
        folder = work / "guides" / _pcbworld_stem(name)
        source = rules = folder / "processed_v9_guide_v3.kicad_pcb"
        if not source.is_file():
            # drc_fix_v9 exits successfully even when it rejects individual boards.
            failures = work / "guides/_failures.json"
            for row in load(failures) if failures.is_file() else ():
                if row["name"] == folder.name:
                    counts = Counter(v["type"] for v in row.get("violations", []))
                    detail = ", ".join(f"{k}={n}" for k, n in sorted(counts.items()))
                    raise ValueError(f"PCBWorld preparation failed for {name} ({detail or row['status']})")
            raise FileNotFoundError(f"Missing PCBWorld guide for {name}")
    else:
        folder = work / "boards" / name
        source, rules = folder / "circuit.reference.kicad_pcb", folder / "circuit.kicad_pcb"
    dest.mkdir()
    board = dest / "board.kicad_pcb"
    shutil.copyfile(source, board)
    rt.copy_project_rules(str(rules), str(board))
    if not board.with_suffix(".kicad_pro").is_file():
        raise FileNotFoundError(f"Missing project for {name}")
    return board


def pad_groups(board):
    """Count components that contain pads, by net. Ignore isolated copper."""
    groups = Counter()
    seen = set()
    board.BuildConnectivity()
    conn = board.GetConnectivity()
    for pad in board.GetPads():
        net = pad.GetNetname()
        if not net or pad.m_Uuid.AsString() in seen:
            continue
        groups[net] += 1
        seen.add(pad.m_Uuid.AsString())
        for other in conn.GetConnectedItems(pad):
            if other.GetClass() == "PAD" and other.GetNetname() == net:
                seen.add(other.m_Uuid.AsString())
    return dict(groups)


def read_groups(python, board):
    # Keep PCBWorld's checker separate from the SWIG-free export and import.
    code = ("import sys; sys.path.insert(0, sys.argv.pop(1)); "
            "import pcbnew, json; from external_bench import pad_groups; "
            "b = pcbnew.LoadBoard(sys.argv[1]); "
            "pcbnew.ZONE_FILLER(b).Fill(b.Zones()); "
            "print(json.dumps(pad_groups(b)), flush=True)")
    out = command([python, "-I", "-c", code, ROOT / "tools", board], capture_output=True, text=True)
    return json.loads(out.stdout)


def koppar_open(work, python, board):
    out = command([python, work / "koppar/scripts/kicad_board.py", "measure", board],
                  capture_output=True, text=True)
    for line in out.stdout.splitlines():
        if "__RESULT__" in line:
            return json.loads(line.split("__RESULT__", 1)[1])["unconnected"]
    raise ValueError("Koppar did not return a ratsnest count")


def errors(report):
    data = load(Path(report["report"]))
    violations = data.get("violations") if isinstance(data, dict) else None
    if not isinstance(violations, list):
        raise ValueError("DRC report has no violations list")
    return Counter(v["type"] for v in violations
                   if isinstance(v, dict) and v.get("severity") == "error"
                   and not v.get("excluded") and "type" in v)


def listed_opens(report):
    """Count KiCad's list of open connections, as the corpus script does. KiCad can cut the list."""
    return len(load(Path(report["report"]))["unconnected_items"])


def _violation_counts(drc_report):
    if "violation_types" in drc_report and drc_report["violation_types"] is not None:
        return dict(drc_report["violation_types"])
    counts = Counter()
    for sig in drc_report.get("signatures", []):
        counts[sig.split("|", 1)[0]] += 1
    return dict(counts)


def drc_truncation(drc_report, *, check_unconnected=False):
    """Return sorted categories that reached KiCad's DRC truncation limit."""
    saturated = [vtype for vtype, count in _violation_counts(drc_report).items() if count >= DRC_TYPE_CAP]
    if check_unconnected and drc_report.get("unconnected_truncated"):
        saturated.append("unconnected_items")
    return sorted(saturated)


def suite_score(suite, before, after, violations, reference=None, *, truncated=False):
    """Use upstream units and denominators. PCBWorld takes per-net group counts."""
    if suite == "pcbworld":
        if not before or before.keys() != after.keys() or any(not 1 <= after[n] <= before[n] for n in before):
            raise ValueError("D3 nets changed or pad groups split")
        if violations < 0:
            raise ValueError("Negative violation count")
        required = sum(g - 1 for g in before.values())
        made = sum(g - after[n] for n, g in before.items())
        result = {"required": required, "made": made, "routability": made / required if required else 1.,
                  "errors": violations, "pass": made == required and violations == 0 and not truncated}
        if truncated:
            result["drc_truncated"] = True
        return result
    if suite == "pcbench":
        if before < 0 or after < 0 or violations < 0:
            raise ValueError("Negative PCBench score count")
        routed = max(0, before - after)
        complete = before > 0 and after == 0
        result = {"connections": before, "routed": routed, "open": after,
                  "complete": complete, "errors": violations,
                  "pass": complete and violations == 0 and not truncated}
        if truncated:
            result["drc_truncated"] = True
        return result
    if before < 0 or after < 0:
        raise ValueError("Negative connection count")
    if suite == "pcb-corpus":
        if violations < 0:
            raise ValueError("Negative violation count")
        ratio = max(0., 1 - after / before) if before else (1. if after == 0 else 0.)
        result = {"connections": before, "open": after, "routed": round(ratio, 4),
                  "errors": violations, "pass": after == 0 and violations == 0 and not truncated}
        if truncated:
            result["drc_truncated"] = True
        return result
    if reference is None:
        raise ValueError("Koppar scoring requires reference error counts")
    capped_types = sorted({t for counter in (violations, reference)
                           for t, count in counter.items() if count >= DRC_TYPE_CAP})
    is_truncated = bool(truncated or capped_types)
    added = violations - reference  # Counter subtraction drops non-positive counts.
    pct = round(100 * max(0., 1 - after / before), 2) if before else (100. if after == 0 else 0.)
    result = {"connections": before, "open": after, "errors": sum(violations.values()),
              "completion_pct": pct, "added_by_type": dict(added), "net_new": sum(added.values()),
              "pass": after == 0 and not added and not is_truncated}
    if is_truncated:
        result["drc_truncated"] = capped_types or True
    return result


def _router_allowed_exits(router_kind):
    return (None, 0, 2) if router_kind == "hyperroute" else (0,)


def hyperroute_score(row, *, router_kind="hyperroute"):
    fresh = rt.new_violations(row["drc"], row["unrouted_baseline"])
    score = row["score"]
    trunc = sorted(set(drc_truncation(row["drc"])) | set(drc_truncation(row["unrouted_baseline"])))
    timed_out = bool(row.get("timed_out"))
    bad_exit = row.get("router_exit") not in _router_allowed_exits(router_kind)
    # A board on which no pad is inside the outline has 0 of 0 connections. Nothing was routed.
    empty = not score["connections"]
    passed = score["unconnected"] == 0 and not empty and not fresh and not trunc and not timed_out and not bad_exit
    out = {**score, "new_violations": fresh, "pass": passed}
    if trunc:
        out["drc_truncated"] = trunc
    if timed_out:
        out["disqualified"] = "timeout"
    elif bad_exit:
        out["disqualified"] = f"router_exit_{row.get('router_exit')}"
    elif empty:
        out["disqualified"] = "no_connection_on_board"
    return out


def annotate_identities(rows, dev_boards):
    """Detect intra-suite duplicates and overlaps with the 29 development boards."""
    seen_content = {}
    seen_stripped_task = {}
    seen_board = {}
    seen_source = {}
    summary = {
        "dev_board_count": len(dev_boards),
        "exact_duplicates": [],
        "same_board_different_rules": [],
        "same_source": [],
        "dev_overlaps": [],
    }
    for row in rows:
        board_id = row["id"]
        overlaps = find_dev_overlaps(
            row,
            dev_boards,
            board_hashes=(row.get("board_sha256"), row.get("reference_sha256"), row.get("stripped_sha256")),
        )
        if overlaps:
            row["dev_overlap"] = overlaps
            summary["dev_overlaps"].append({"id": board_id, "matches": overlaps})

        content_hash = row.get("content_sha256")
        stripped_hash = row.get("stripped_sha256")
        rules_hash = row.get("rules_sha256")
        board_hash = row.get("board_sha256")
        source_key = (row.get("source") or "").strip().casefold()

        duplicate_of = None
        duplicate_reason = None
        if content_hash and content_hash in seen_content:
            duplicate_of = seen_content[content_hash]
            duplicate_reason = "identical_input"
        elif stripped_hash and rules_hash and (stripped_hash, rules_hash) in seen_stripped_task:
            duplicate_of = seen_stripped_task[(stripped_hash, rules_hash)]
            duplicate_reason = "identical_stripped_input"

        if duplicate_of is not None:
            row["duplicate_of"] = duplicate_of
            row["duplicate_reason"] = duplicate_reason
            summary["exact_duplicates"].append({
                "id": board_id,
                "duplicate_of": duplicate_of,
                "reason": duplicate_reason,
                "content_sha256": content_hash,
            })
        else:
            if content_hash:
                seen_content[content_hash] = board_id
            if stripped_hash and rules_hash:
                seen_stripped_task[(stripped_hash, rules_hash)] = board_id
            same_board = None
            if board_hash and board_hash in seen_board:
                same_board = seen_board[board_hash]
            elif stripped_hash and stripped_hash in seen_board:
                same_board = seen_board[stripped_hash]
            if same_board is not None:
                row["same_board_as"] = same_board
                summary["same_board_different_rules"].append({
                    "id": board_id,
                    "same_board_as": same_board,
                    "board_sha256": board_hash,
                })
            if source_key and source_key in seen_source:
                row["same_source_as"] = seen_source[source_key]
                summary["same_source"].append({
                    "id": board_id,
                    "same_source_as": seen_source[source_key],
                    "source": row["source"],
                })

        if board_hash and board_hash not in seen_board:
            seen_board[board_hash] = board_id
        if stripped_hash and stripped_hash not in seen_board:
            seen_board[stripped_hash] = board_id
        if source_key and source_key not in seen_source:
            seen_source[source_key] = board_id
    return summary


def _router_args_for(router_kind, threads):
    if router_kind == "freerouting":
        return [f"--router.max_threads={threads}"]
    return ["--threads", str(threads), "--explain-unrouted"]


def one(work, suite, name, folder, router, python, cap, threads=16):
    board = stage(work, suite, name, folder)
    inputs = {f.name: _sha256_file(f) for f in sorted(folder.glob("board.kicad_*"))}
    rules_hashes = {k: v for k, v in inputs.items() if k != "board.kicad_pcb"}
    result = {
        "input_sha256": inputs,
        "board_sha256": inputs["board.kicad_pcb"],
        "rules_sha256": content_digest(rules_hashes),
        "content_sha256": content_digest(inputs),
    }
    if suite == "pcb-corpus":
        ref_board = work / "corpus/boards" / name / "board.kicad_pcb"
        if ref_board.is_file():
            result["reference_sha256"] = _sha256_file(ref_board)
    out = folder / "route"
    keep = suite in ("pcb-corpus", "pcbworld")
    router_kind = rt.router_kind(str(router))
    reader = PCBNEW_READER if suite == "pcbench" else READER
    refill = suite != "pcbench"
    try:
        row = rt.run(str(board), str(out), str(router), _router_args_for(router_kind, threads),
                     keep_pours=keep, route_timeout=cap, refill=refill, reader=reader)
        result.update(timed_out=row["timed_out"], router_exit=row["router_exit"],
                      **{k: v for k, v in row.items() if k.startswith("gap_")})
        if suite == "pcbench":
            for key in ("provenance", "copper"):
                if key in row:
                    result[key] = row[key]
            dsn = out / "board.dsn"
            if dsn.is_file():
                result["dsn_sha256"] = _sha256_file(dsn)
        session = out / "board.ses"
        if session.is_file():
            result["session_sha256"] = _sha256_file(session)
        stripped, routed = out / board.name, out / "board.routed.kicad_pcb"
        if stripped.is_file():
            result["stripped_sha256"] = _sha256_file(stripped)
        if "error" in row:
            if suite == "pcbench" and not row["timed_out"]:
                result["router_stderr"] = row.get("router_stderr", "")
                result["router_stdout"] = row.get("router_stdout", "")
            return dict(result, error=row["error"])
        trunc_info = {}
        routed_trunc = drc_truncation(row["drc"], check_unconnected=(suite == "pcb-corpus"))
        base_trunc = drc_truncation(row["unrouted_baseline"])
        if routed_trunc:
            trunc_info["routed"] = routed_trunc
        if base_trunc:
            trunc_info["unrouted_baseline"] = base_trunc
        if suite == "pcbworld":
            external = suite_score(suite, read_groups(python, stripped), read_groups(python, routed),
                                   row["drc"]["violations"], truncated=bool(routed_trunc))
        elif suite == "pcbench":
            sc = row["score"]
            external = suite_score(suite, sc["connections"], sc["unconnected"],
                                   row["drc"]["violations"], truncated=bool(routed_trunc))
        elif suite == "pcb-corpus":
            # The corpus baseline counts the supplied unfilled input, then refills the output.
            initial = rt.drc(str(board), refill=False)
            initial_trunc = drc_truncation(initial, check_unconnected=True)
            if initial_trunc:
                trunc_info["initial"] = initial_trunc
            external = suite_score(suite, listed_opens(initial), listed_opens(row["drc"]),
                                   row["drc"]["violations"], truncated=bool(routed_trunc))
        else:
            reference = rt.drc(str(board), refill=True)
            routed_err = errors(row["drc"])
            ref_err = errors(reference)
            routed_err_trunc = [t for t, c in routed_err.items() if c >= DRC_TYPE_CAP]
            if routed_err_trunc:
                trunc_info["routed"] = sorted(set(trunc_info.get("routed", [])) | set(routed_err_trunc))
            ref_trunc = sorted(set(drc_truncation(reference)) | {t for t, c in ref_err.items() if c >= DRC_TYPE_CAP})
            if ref_trunc:
                trunc_info["reference"] = ref_trunc
            external = suite_score(suite, koppar_open(work, python, stripped), koppar_open(work, python, routed),
                                   routed_err, ref_err,
                                   truncated=bool(trunc_info.get("routed") or ref_trunc))
        if row.get("timed_out"):
            external["pass"] = False
            external["disqualified"] = "timeout"
        elif row.get("router_exit") not in _router_allowed_exits(router_kind):
            external["pass"] = False
            external["disqualified"] = f"router_exit_{row.get('router_exit')}"
        if trunc_info:
            result["drc_truncated"] = trunc_info
        return dict(result, suite_score=external, hyperroute=hyperroute_score(row, router_kind=router_kind))
    except (Exception, SystemExit) as exc:  # a board from outside can fail in each step: keep its row and reason
        return dict(result, error=f"{type(exc).__name__}: {exc}")


def _row_counts_as_pass(row, key):
    return (
        "error" not in row
        and not row.get("timed_out")
        and row.get(key, {}).get("pass") is True
    )


def attempt(work, suite, index, entry, router, python, cap, threads):
    """Route and score one board. Save its row at once, so that a stop does not lose it."""
    folder = work / str(index)
    load_before = os.getloadavg()[0] if hasattr(os, "getloadavg") else None
    try:
        if "sealed" in entry:
            raise ValueError(f"Refused: {entry['sealed']} is a held-out board (plan item 134)")
        data = one(work, suite, entry["id"], folder, router, python, cap, threads)
    except (Exception, SystemExit) as exc:
        data = {"error": f"{type(exc).__name__}: {exc}"}
    row = {**entry, "artifact_dir": str(index), "threads": threads, **data}
    if load_before is not None:
        row["host_load"] = [round(load_before, 1), round(os.getloadavg()[0], 1)]
    folder.mkdir(exist_ok=True)
    _write_json_atomic(folder / "row.json", row)
    return row


def saved_rows(work, rows, resume):
    """Read the finished rows of earlier parts. Keep the files of a stopped attempt under a new name."""
    done = {}
    for index, entry in enumerate(rows):
        folder = work / str(index)
        if not folder.exists():
            continue
        if not resume:
            raise FileExistsError(f"Refusing to overwrite existing artifact folder {folder}")
        if (folder / "row.json").is_file():
            done[index] = load(folder / "row.json")
            if done[index]["id"] != entry["id"]:
                raise ValueError(f"{folder} holds {done[index]['id']}, not {entry['id']}")
        else:
            n = 1
            while (work / f"{index}.stopped-{n}").exists():
                n += 1
            folder.rename(work / f"{index}.stopped-{n}")
    return done


def run_totals(results, expected):
    unique_rows = [r for r in results if "duplicate_of" not in r]
    disjoint_rows = [r for r in unique_rows if not r.get("dev_overlap")]
    return {
        "expected": expected,
        "attempts": len(results),
        "missing_expected": max(0, expected - len(results)),
        "unique_boards": len(unique_rows),
        "duplicate_boards": len(results) - len(unique_rows),
        "dev_overlap_boards": len(unique_rows) - len(disjoint_rows),
        "disjoint_unique_boards": len(disjoint_rows),
        "unscored": sum("error" in r for r in results),
        "refused_sealed": sum("sealed" in r for r in results),
        "truncated_drc": sum(bool(r.get("drc_truncated")) for r in results),
        "timed_out": sum(bool(r.get("timed_out")) for r in results),
        "no_connection_on_board": sum(r.get("hyperroute", {}).get("connections") == 0 for r in results),
        "not_complete": sum(not r.get("hyperroute", {}).get("connections") or r["hyperroute"]["unconnected"] != 0
                            for r in results),
        "suite_pass": sum(_row_counts_as_pass(r, "suite_score") for r in unique_rows),
        "identity_pass": sum(_row_counts_as_pass(r, "hyperroute") for r in unique_rows),
        "disjoint_suite_pass": sum(_row_counts_as_pass(r, "suite_score") for r in disjoint_rows),
        "disjoint_identity_pass": sum(_row_counts_as_pass(r, "hyperroute") for r in disjoint_rows),
        "raw_suite_pass": sum(_row_counts_as_pass(r, "suite_score") for r in results),
        "raw_identity_pass": sum(_row_counts_as_pass(r, "hyperroute") for r in results),
    }


def run_set(report, work, rows, router, python, *, dev_boards=None, threads=16, jobs=1, minutes=None,
            resume=False):
    """Route the boards that have no saved row. `minutes` starts no new board after that time."""
    results_path = work / "results.json"
    if results_path.exists():
        raise FileExistsError(f"Refusing to overwrite existing {results_path}")
    done = saved_rows(work, rows, resume)
    report["status"] = "partial"
    todo = [i for i in range(len(rows)) if i not in done]
    end = None if minutes is None else time.monotonic() + 60 * minutes

    def save(index, row):
        done[index] = row
        # An interrupted set must not look like a complete run.
        _write_json_atomic(work / "partial.json", {**report, "rows": [done[i] for i in sorted(done)]})
        print(f"{len(done)}/{len(rows)} {row['id']}: {row.get('error') or row['hyperroute']['pass']}", flush=True)

    args = (router, python, report["cap_seconds"], threads)
    if jobs == 1:
        for index in todo:
            if end is not None and time.monotonic() >= end:
                break
            save(index, attempt(work, report["suite"], index, rows[index], *args))
    else:
        with ProcessPoolExecutor(jobs) as pool:
            running = {}
            while todo or running:
                while todo and len(running) < jobs and (end is None or time.monotonic() < end):
                    index = todo.pop(0)
                    running[pool.submit(attempt, work, report["suite"], index, rows[index], *args)] = index
                if not running:
                    break
                future = next(as_completed(running))
                save(running.pop(future), future.result())
    results = report["rows"] = [done[i] for i in sorted(done)]
    boards_ref = load_dev_boards() if dev_boards is None else dev_boards
    report["identities"] = annotate_identities(results, boards_ref)
    report["totals"] = run_totals(results, report["expected"])
    complete = len(results) == report["expected"]
    if not complete:
        report["status"] = "partial"
        _write_json_atomic(work / "partial.json", report)
        return 1
    report["status"] = "complete"
    _write_json_atomic(results_path, report)
    partial_path = work / "partial.json"
    if partial_path.exists():
        partial_path.unlink()
    print(results_path)
    return int(report["totals"]["unscored"] != 0)


def _point_gap(p, a, b):
    delta = b - a
    t = ((p - a) / delta).real if delta else 0
    return abs(p - a - min(1, max(0, t)) * delta)


def _segment_gap(a, b, c, d):
    def side(x, y, z):
        return ((y - x).conjugate() * (z - x)).imag

    if side(a, b, c) * side(a, b, d) < 0 and side(c, d, a) * side(c, d, b) < 0:
        return 0
    return min(_point_gap(a, c, d), _point_gap(b, c, d), _point_gap(c, a, b), _point_gap(d, a, b))


def validate_srj(source, routed):
    """Check the source frame and the exported copper independently. Units are mm."""
    def point(p):
        return complex(p["x"], p["y"])

    def check(condition, message):
        if not condition:
            raise ValueError(message)

    original, output = dict(source), dict(routed)
    kept, traces = original.pop("traces", []), output.pop("traces")
    check(original == output and (not kept or traces[-len(kept):] == kept), "changed problem or fixed copper")
    layers = set(tscircuit_bridge.srj_layers(source["layerCount"]))
    margin = source.get("clearance", source.get("defaultObstacleMargin"))
    box = source["bounds"]
    edge = source.get("minBoardEdgeClearance", margin)
    diameter = source.get("minViaDiameter", source.get("minViaPadDiameter"))
    nets = {n["name"]: n for n in source["connections"]}
    owners = {n["id"]: n["name"] for n in nets.values() if "id" in n}
    copper = {name: [] for name in nets}
    trace_ids = set()
    for index, trace in enumerate(traces):
        name = owners.get(trace["connection_name"], trace["connection_name"])
        if index < len(traces) - len(kept):
            check(trace.get("connection_id") == nets[name].get("id") and trace["connection_name"] == name,
                  "changed connection id")
            check(bool(trace.get("pcb_trace_id")), "missing trace id")
        if "pcb_trace_id" in trace:
            check(trace["pcb_trace_id"] not in trace_ids, "duplicate trace id")
            trace_ids.add(trace["pcb_trace_id"])
        check(trace["type"] == "pcb_trace", "unknown trace type")
        previous = None
        check(bool(trace["route"]), "empty route")
        for item in trace["route"]:
            p = point(item)
            if item["route_type"] == "via":
                check({item["from_layer"], item["to_layer"]} == {"top", "bottom"} and
                      item.get("via_diameter", diameter) == diameter and
                      item.get("hole_diameter", source["minViaHoleDiameter"]) == source["minViaHoleDiameter"],
                      "invalid via")
                copper[name].append((p, p, layers, diameter / 2))
                previous = None
            else:
                z, width = item["layer"], item["width"]
                check(item["route_type"] == "wire" and z in layers and width >= source["minTraceWidth"],
                      "invalid wire")
                if previous is not None:
                    check(previous["layer"] == z and previous["width"] == width and point(previous) != p, "wire transition")
                    copper[name].append((point(previous), p, {z}, width / 2))
                previous = item

    checked = []
    for name, parts in copper.items():
        net = nets[name]
        gap = net.get("clearance", margin)
        for a, b, span, radius in parts:
            for p in (a, b):
                check(min(p.real - box["minX"], box["maxX"] - p.real, p.imag - box["minY"],
                          box["maxY"] - p.imag) >= edge + radius - 1e-9, "board edge")
            for c, d, other, r, clearance in checked:
                check(not span & other or _segment_gap(a, b, c, d) >= radius + r + max(gap, clearance) - 1e-9,
                      "net clearance")
            for obstacle in source["obstacles"]:
                if not span.intersection(obstacle["layers"]) or any(
                        owners.get(key, key) == name for key in obstacle["connectedTo"]):
                    continue
                center = point(obstacle["center"])
                w, h = obstacle["width"] / 2, obstacle["height"] / 2
                corners = [center + complex(x, y) for x, y in ((w, h), (w, -h), (-w, -h), (-w, h))]
                check((abs((a - center).real) > w or abs((a - center).imag) > h) and
                      min(_segment_gap(a, b, c, d) for c, d in zip(corners, corners[1:] + corners[:1]))
                      >= gap + radius - 1e-9, "obstacle clearance")
        checked.extend((*part, gap) for part in parts)
        # Walk touching copper, including branch points in the middle of a wire.
        terminals = net["pointsToConnect"]

        def touches(part, pin):
            a, b, span, _ = part
            return pin["layer"] in span and _point_gap(point(pin), a, b) <= 0.001

        reached = {i for i, part in enumerate(parts) if touches(part, terminals[0])}
        pending = list(reached)
        while pending:
            a, b, span, radius = parts[pending.pop()]
            for i, (c, d, other, r) in enumerate(parts):
                if i not in reached and span & other and _segment_gap(a, b, c, d) <= radius + r + 1e-9:
                    reached.add(i)
                    pending.append(i)
        check(all(any(touches(parts[i], pin) for i in reached) for pin in terminals), "disconnected terminal")


def run_srj_set(folder, work, router, threads, cap):
    """Run each local SRJ problem once. Report excluded inputs separately from route failures."""
    paths = sorted(p for p in folder.rglob("*") if p.is_file() and p.suffix.lower() in (".json", ".srj"))
    if not paths:
        raise ValueError("no SRJ files")
    work.mkdir(parents=True)
    rows = []
    for index, path in enumerate(paths):
        output = work / f"{index}.json"
        row = {"source": path.relative_to(folder).as_posix(), "input_sha256": _sha256_file(path),
               "pass": False, "unsupported_exclusions": 0}
        rows.append(row)
        try:
            proc = rt.run_hidden([str(router), "--srj-in", str(path), "--srj-out", str(output),
                                  "--threads", str(threads)], capture_output=True, text=True, timeout=cap)
            row["exit_code"] = proc.returncode
            if proc.returncode:
                row["error"] = proc.stderr.strip()
                match = re.match(r"error: SRJ unsupported_exclusions=(\d+):", row["error"])
                if match:
                    row["unsupported_exclusions"] = int(match[1])
                continue
            source = load(path)
            validate_srj(source, load(output))
            row.update(problem_id=source.get("problemId", source.get("id")), output_sha256=_sha256_file(output))
            row["pass"] = True
        except (OSError, ValueError, KeyError, TypeError, subprocess.TimeoutExpired) as exc:
            row["error"] = str(exc)
    result = {"suite": "srj", "router_sha256": _sha256_file(router), "threads": threads, "cap_seconds": cap,
              "expected": len(rows), "passed": sum(row["pass"] for row in rows),
              "excluded_problems": sum(bool(row["unsupported_exclusions"]) for row in rows),
              "unsupported_exclusions": sum(row["unsupported_exclusions"] for row in rows), "rows": rows}
    _write_json_atomic(work / "run.json", result)
    return int(result["passed"] != len(rows))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("suite", choices=(*SETS, "srj"))
    parser.add_argument("--srj-dir", type=Path, help="directory of licensed local SRJ files")
    parser.add_argument("--scratch", type=Path, required=True, help="new directory outside this repository")
    parser.add_argument("--resume", action="store_true", help="continue a stopped run in the same scratch directory")
    parser.add_argument("--prepare-only", action="store_true", help="download and prepare the boards, but route none")
    parser.add_argument("--part-minutes", type=float, help="start no new board after this time")
    parser.add_argument("--jobs", type=int, default=1, help="boards at a time (default 1)")
    parser.add_argument("--threads", type=int, default=16, help="router threads for each board (default 16)")
    parser.add_argument("--router", type=Path, required=True, help="HyperRoute executable or Freerouting .jar")
    parser.add_argument("--kicad-python", type=Path, help="KiCad Python for upstream preparation and checks")
    parser.add_argument("--cap", type=int, help="local router limit in seconds for PCBWorld, PCBench or SRJ")
    args = parser.parse_args(argv)
    work = args.scratch.resolve()
    if work == ROOT or ROOT in work.parents or work.exists() != args.resume:
        parser.error("use a new scratch directory outside the repository, or --resume for a stopped run")
    if args.jobs < 1 or args.threads < 1 or (args.part_minutes is not None and args.part_minutes <= 0):
        parser.error("--jobs, --threads and --part-minutes must be positive")
    if args.suite == "srj":
        if (not args.srj_dir or not args.srj_dir.is_dir() or not args.router.is_file() or
                not args.cap or args.cap < 1 or args.resume or args.prepare_only or args.jobs != 1 or
                args.part_minutes or args.kicad_python or args.router.suffix.lower() == ".jar"):
            parser.error("srj needs --srj-dir, a HyperRoute executable, a positive --cap and one fresh run")
        return run_srj_set(args.srj_dir.resolve(), work, args.router.resolve(), args.threads, args.cap)
    if args.srj_dir:
        parser.error("--srj-dir requires the srj suite")
    count, cap, sources = SETS[args.suite]
    if cap is None:
        if not args.cap or args.cap < 1:
            parser.error(f"{args.suite} requires a positive local --cap")
    elif args.cap is not None:
        parser.error("this set has a fixed timeout")
    if args.suite not in ("pcb-corpus", "pcbench") and not args.kicad_python:
        parser.error("this set requires --kicad-python")
    python = args.kicad_python.resolve(strict=True) if args.kicad_python else None
    router = args.router.resolve(strict=True)
    router_kind = rt.router_kind(str(router))
    if not router.is_file() or router_kind not in ("hyperroute", "freerouting"):
        parser.error("expected a HyperRoute executable or Freerouting .jar")
    if args.suite == "pcbench":
        # The adapter calls pcbnew in this process for both routers.
        if python and python != Path(sys.executable).resolve():
            parser.error("run PCBench with the KiCad Python interpreter")
        python = Path(sys.executable)
    elif router_kind != "hyperroute":
        parser.error("use a Freerouting jar only for PCBench")
    versions = check_versions(python)
    report = {"suite": args.suite, "expected": count, "cap_seconds": cap or args.cap,
              "cap_source": "local" if cap is None else "upstream harness",
              "sources": {SOURCES[k][0]: SOURCES[k][1] for k in sources}, "checkers": versions,
              "rules": "suite project and custom rules", "attempts_per_board": 1,
              "router_sha256": _sha256_file(router),
              "adapter_sha256": _sha256_file(Path(__file__)),
              "replay_argv": [sys.executable, str(Path(__file__).resolve()),
                              *(sys.argv[1:] if argv is None else argv)]}
    if args.suite == "pcbench":
        report.update(router_kind=router_kind, threads=args.threads, rules="legacy board setup and net classes")
    header = work / "run.json"
    if args.resume:
        first = load(header)
        # The command can change between two parts. The inputs, the router and the limits cannot.
        changed = [k for k in report if k != "replay_argv" and report[k] != first.get(k)]
        if changed:
            parser.error("--resume needs the same run. Different: " + ", ".join(changed))
        report = first
        rows = manifest(work, args.suite)
    else:
        work.mkdir(parents=True)
        for key in sources:
            fetch(work, key)
        rows = manifest(work, args.suite)
        prepare(work, args.suite, rows, python, args.jobs)
        _write_json_atomic(header, report)
    if args.prepare_only:
        print(header)
        return 0
    return run_set(report, work, rows, router, python, threads=args.threads, jobs=args.jobs,
                   minutes=args.part_minutes, resume=args.resume)


if __name__ == "__main__":
    sys.exit(main())
