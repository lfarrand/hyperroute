#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Convert a Standard folder, JSON files or one Pro archive offline.

Run easyeda_to_kicad.py INPUT... -o NEW_DIRECTORY [--name NAME].
--converter accepts a standalone executable taking OUTPUT NAME INPUT...
Build it with KR_EASYEDA_PROJECT_MAIN defined in easyeda_project_converter.cpp
and link kr_core. With no executable the tool can link a local --core archive.
"""

import argparse
import json
import os
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def converter(args, temp):
    binary = args.converter or shutil.which("easyeda-convert")
    if binary:
        return binary
    core = args.core or ROOT / "build" / "libkr_core.a"
    if not core.is_file():
        raise ValueError("Supply --converter or a local libkr_core.a with --core")
    binary = temp / "easyeda-convert"
    subprocess.run(
        [
            os.environ.get("CXX", "c++"),
            "-std=c++20",
            "-ffp-contract=off",
            "-DKR_EASYEDA_PROJECT_MAIN",
            "-I",
            ROOT / "include",
            "-I",
            ROOT / "src",
            ROOT / "src/easyeda_project_converter.cpp",
            core,
            core.with_name("libkr_worker_io.a"),
            "-pthread",
            "-o",
            binary,
        ],
        check=True,
    )
    return binary


def violations(data, check):
    """Keep stable fields only. A missing result is never an empty check."""
    if check == "erc":
        sheets = data["sheets"]
        if not isinstance(sheets, list) or not sheets:
            raise ValueError("missing sheets")
        groups = [(s["path"], s["violations"]) for s in sheets]
    else:
        groups = [(key, data[key]) for key in ("violations", "unconnected_items", "schematic_parity")]
    findings = []
    for group, items in groups:
        if not isinstance(items, list):
            raise TypeError("invalid violation list")
        for item in items:
            findings.append(
                {
                    "location": group,
                    "type": item["type"],
                    "severity": item["severity"],
                    "description": item["description"],
                    "items": sorted(v["description"] for v in item.get("items", [])),
                }
            )
    return sorted(findings, key=lambda v: json.dumps(v, sort_keys=True))


def run_check(cli, project, check, temp):
    if not cli:
        return {"status": "skipped", "reason": "kicad-cli unavailable"}
    kind = "sch" if check == "erc" else "pcb"
    report = temp / (check + ".json")
    command = [cli, kind, check, "--format", "json", "--output", report]
    if kind == "pcb":
        command.extend(["--refill-zones", "--schematic-parity"])
    command.append(project.name + ".kicad_" + kind)
    try:
        result = subprocess.run(
            command, check=False, cwd=project.parent, capture_output=True, timeout=180
        )
        if result.returncode:
            return {"status": "failed", "reason": f"kicad-cli exited {result.returncode}"}
        findings = violations(json.loads(report.read_text(encoding="utf-8")), check)
        return {"status": "findings" if findings else "clean", "findings": findings}
    except (OSError, subprocess.TimeoutExpired, ValueError, KeyError, TypeError) as exc:
        return {"status": "failed", "reason": type(exc).__name__}


def cleanup(project, cli, temp):
    output = project.parent
    conversion = json.loads((output / "conversion_report.json").read_text(encoding="utf-8"))
    # KiCad may create a local preferences file or save project settings.
    scratch = temp / "checks"
    if cli:
        shutil.copytree(output, scratch)
    checks = {k: run_check(cli, scratch / project.name, k, temp) for k in ("erc", "drc")}
    tasks = conversion["mismatches"] + conversion["losses"] + conversion["cleanup"]
    lines = ["# Import cleanup", "", "Review before ordering.", ""]
    for name, check in checks.items():
        lines.append(f"## {name.upper()} — {check['status']}")
        if "reason" in check:
            lines.append(f"- [ ] Run {name.upper()} again ({check['reason']})")
        for item in check.get("findings", []):
            tasks.append(
                f"{name.upper()} {item['severity']} {item['location']} "
                f"{item['type']} — {item['description']} " + ", ".join(item["items"])
            )
        lines.append("")
    lines.append("## Checklist")
    for task in tasks:
        # Quote source-controlled text so it cannot insert Markdown links or HTML.
        plain = " ".join(task.splitlines())
        lines.append("- [ ] " + "".join("\\" + c if c in r"\[]<>!*_()" else c for c in plain))
    summary = {"checks": checks, "isomorphic": conversion["isomorphic"], "actions": tasks}
    (output / "import_cleanup_report.json").write_text(
        json.dumps(summary, indent=2, sort_keys=True) + "\n", encoding="utf-8", newline="\n"
    )
    (output / "import_cleanup_report.md").write_text(
        "\n".join(lines) + "\n", encoding="utf-8", newline="\n"
    )
    return int(any(v["status"] == "failed" for v in checks.values()))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("inputs", nargs="+", type=Path)
    parser.add_argument("-o", "--output", required=True, type=Path)
    parser.add_argument("--name", help="Project basename (default is the output folder name)")
    parser.add_argument("--converter", default=os.environ.get("KR_EASYEDA_CONVERTER"))
    parser.add_argument("--core", type=Path)
    parser.add_argument("--kicad-cli", type=Path)
    args = parser.parse_args(argv)
    name = args.name or args.output.name
    if args.output.exists() or args.output.is_symlink():
        parser.error("Output must be a new directory")
    cli = args.kicad_cli.resolve() if args.kicad_cli else shutil.which("kicad-cli")
    try:
        with tempfile.TemporaryDirectory() as tmp:
            temp = Path(tmp)
            subprocess.run([converter(args, temp), args.output, name, *args.inputs], check=True)
            return cleanup(args.output / name, cli, temp)
    except (ValueError, OSError, subprocess.CalledProcessError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    raise SystemExit(main())
