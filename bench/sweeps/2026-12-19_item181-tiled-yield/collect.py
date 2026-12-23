# SPDX-License-Identifier: AGPL-3.0-or-later
"""Collect one synthetic pair in a reserved Windows router slot."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

import pcbnew

import replay
import kicad_roundtrip as kr


def sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def preflight(folder):
    cli = kr.run_hidden(["kicad-cli", "version"], capture_output=True, check=True, text=True)
    if cli.stdout.strip() != "10.0.9" or pcbnew.GetBuildVersion() != "10.0.9":
        raise RuntimeError("KiCad 10.0.9 required")
    check = """$ErrorActionPreference = 'Stop'
    $active = Get-Process | Where-Object { $_.Name -match '^(hyperroute.*|kr_tests.*|.*gpu2.*)$' }
    if ($active) { throw ($active | Select-Object Name, Id | Out-String) }
    (Get-CimInstance Win32_OperatingSystem).FreePhysicalMemory"""
    free_kib = int(subprocess.check_output(["pwsh", "-NoProfile", "-Command", check],
                                          creationflags=subprocess.CREATE_NO_WINDOW))
    disk = shutil.disk_usage(folder).free
    print(f"KiCad 10.0.9, no competing routers, free {free_kib} KiB RAM, {disk} bytes disk", flush=True)
    if free_kib < 24 * 1024**2 or disk < 8 * 1024**3:
        raise RuntimeError("need 24 GiB free memory and 8 GiB free disk")


def collect(router, board, folder, size):
    reader = kr.BoardReader(False)
    folder.mkdir(parents=True)
    preflight(folder)
    stripped, dsn = kr.prepare(str(board), str(folder), reader=reader)
    baseline = kr.drc(stripped)
    rules = kr.project_rules(str(board))
    pair = dict(tiles=size, kicad="10.0.9", binary_sha256=sha(router), dsn_sha256=sha(dsn),
                board_sha256=sha(board), project_sha256=sha(board.with_suffix(".kicad_pro")),
                project_rules=rules)
    for name, limit in (("current", replay.LIMIT), ("disabled", 0)):
        ses = str(folder / (name + ".ses"))
        report = folder / (name + ".route.json")
        routed = str(folder / (name + ".kicad_pcb"))
        args = replay.COMMON + [str(limit)]
        _, cmd = kr.router_command(str(router), dsn, ses, str(report), rules, args)
        if sha(router) != pair["binary_sha256"] or sha(dsn) != pair["dsn_sha256"]:
            raise RuntimeError("binary or DSN changed")
        preflight(folder)
        print(board.stem, name, "start", flush=True)
        with (folder / (name + ".log")).open("wb") as stream:
            with kr.windows_job_process(cmd, stdout=stream, stderr=stream) as (proc, _):
                code = proc.wait()
        if code not in (0, 2) or not kr.session_usable(ses):
            raise RuntimeError(f"router exit {code}, see {name}.log")
        r = json.loads(report.read_text(encoding="utf-8"))
        if r["large_pages"]["requested"] or r["stopped_early"]:
            raise ValueError("unexpected page mode or interrupted run")
        phases = r["phases"]
        if sum(p["expansions"] for p in phases) != r["expansions"]:
            raise ValueError("phase totals disagree")
        pool, = [p["budget"]["limit"] for p in phases if p["phase"] == "second chance"]
        kr.import_ses(stripped, ses, routed, reader=reader)
        new = kr.new_violations(kr.drc(routed), baseline)
        score, _ = kr.scored(stripped, routed, False, False, r, reader=reader)
        fields = ("connections", "connections_routed", "expansions", "iterations", "workers",
                  "stopped_early", "yield_stop_exp")
        keys = ("phase", "expansions", "coarse_expansions", "conflict_nets")
        arm = {key: r[key] for key in fields}
        arm.update(args=args, ses_sha256=sha(ses), score=score, new_violations=len(new), pool=pool,
                   yield_notes=[s for s in r["notes"] if "on marginal yield" in s],
                   passes=[{k: p[k] for k in keys} for p in phases if p["phase"].startswith("negotiate ")])
        pair[name] = arm
        (folder / "pair.json").write_text(json.dumps(pair, indent=2) + "\n", encoding="utf-8")
        print(board.stem, name, "pass count", r["iterations"], score, "new violations", len(new), flush=True)
        replay.check_arm(arm, limit, 1458 * size)
    result = replay.compare(pair)
    (folder / "comparison.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("router", type=Path)
    parser.add_argument("corpus", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("size", type=int, choices=replay.SIZES)
    options = parser.parse_args()
    stem = f"video-{options.size}x"
    collect(options.router, options.corpus / stem / (stem + ".kicad_pcb"),
            options.output / stem, options.size)
