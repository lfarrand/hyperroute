# SPDX-License-Identifier: AGPL-3.0-or-later
"""Re-export hash-matched originals and compare their DSN contents with the archived inputs."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys

repo = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(repo / "tools"))
import kicad_roundtrip as kicad

markers = ["HR_PAD_V1_", "kr_graphic|", "(wire_keepout", "(via_keepout", "(keepout"]


def copy_original(source, target, expected):
    if expected is None:
        if source.exists():
            raise ValueError(f"unexpected project file {source}")
        return
    data = source.read_bytes()
    if hashlib.sha256(data).hexdigest() != expected:
        # KiCad's demos on Windows use CRLF. Require the exact archived digest after conversion.
        data = data.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
    if hashlib.sha256(data).hexdigest() != expected:
        raise ValueError(f"source hash differs for {source}")
    target.write_bytes(data)


def body(dsn):
    first, rest = dsn.read_text(encoding="utf-8").split("\n", 1)
    if not first.startswith("(pcb "):
        raise ValueError(f"missing DSN filename line in {dsn}")
    return rest


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("saved", type=Path)
    parser.add_argument("demos", type=Path)
    parser.add_argument("new_capture", type=Path)
    args = parser.parse_args()
    manifest = json.loads((args.saved / "input-manifest.json").read_text(encoding="utf-8-sig"))
    args.new_capture.mkdir()
    revision = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=repo, text=True).strip()
    result = dict(source_revision=revision, boards={})
    rows = []
    for name, meta in manifest["boards"].items():
        root = args.demos if meta["suite"] == "demos" else repo / "bench/corpus/krt"
        source, = root.rglob(meta["source"])
        target = args.new_capture / "original" / name / source.name
        target.parent.mkdir(parents=True)
        copy_original(source, target, meta["source_sha256"])
        copy_original(source.with_suffix(".kicad_pro"), target.with_suffix(".kicad_pro"), meta["project_sha256"])
        if source.with_suffix(".kicad_dru").exists():
            raise ValueError(f"{name}: archived manifest does not fingerprint custom rules")
        _, fresh = kicad.prepare(str(target), str(args.new_capture / "ab/dsns"))
        fresh = Path(fresh)
        saved = args.saved / "ab/dsns" / fresh.name
        if hashlib.sha256(saved.read_bytes()).hexdigest() != meta["dsn_sha256"]:
            raise ValueError(f"saved DSN hash differs for {name}")
        old, new = body(saved), body(fresh)
        rules = kicad.project_rules(str(target))
        rows.append(dict(board=name, source_sha256=meta["source_sha256"], project_sha256=meta["project_sha256"],
                         saved_dsn_sha256=meta["dsn_sha256"], identical_body=old == new,
                         saved_body_sha256=hashlib.sha256(old.encode()).hexdigest(),
                         current_body_sha256=hashlib.sha256(new.encode()).hexdigest(),
                         saved_counts=[old.count(m) for m in markers], current_counts=[new.count(m) for m in markers],
                         project_rules_match=rules == meta["project_rules"]))
        result["boards"][name] = dict(meta, dsn_sha256=hashlib.sha256(fresh.read_bytes()).hexdigest(),
                                      project_rules=rules)
    (args.new_capture / "input-manifest.json").write_text(json.dumps(result, indent=2) + "\n")
    (args.new_capture / "export-audit.json").write_text(json.dumps(dict(markers=markers, rows=rows), indent=2) + "\n")


if __name__ == "__main__":
    main()
