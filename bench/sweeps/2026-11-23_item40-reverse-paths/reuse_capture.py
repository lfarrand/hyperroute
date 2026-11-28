"""Prepare a fresh native control from a pinned demo and reuse an immutable historical search capture."""
import argparse
import json
import shutil
from pathlib import Path

from judge import BOARDS, HISTORY, check_replay, load, rule_hashes, sha
from recheck import dsn_body


def reuse(source, handoff, target):
    import kicad_roundtrip as kr

    board = source.stem
    manifest = load(handoff / "input-manifest.json")
    if (manifest["board"] != board or manifest["source_sha256"] != sha(source)
            or manifest["rules_sha256"] != rule_hashes(source) or "10.0.8" not in manifest["kicad_package"]):
        raise ValueError("raw capture inputs differ from installed demo")
    original = handoff / "evidence/routed-input.dsn"
    if sha(original) != manifest["dsn_sha256"]:
        raise ValueError("wrong original routed DSN")
    report = handoff / f"{board}.route.json"
    selected = check_replay(load(HISTORY / "runs" / f"default_{board}.route.json"), load(report), board)
    index = handoff / f"{board}.ses.cases.jsonl"
    rows = [json.loads(s) for s in index.read_text(encoding="utf-8").splitlines()]
    expected = {f"trial-{i}.ses" for i in range(1, BOARDS[board] + 1)}
    if (len(rows) != len(selected) or {(r["net"], r["pad"]) for r in rows} != set(selected)
            or {r["file"] for r in rows} != expected or {p.name for p in handoff.glob("trial-*.ses")} != expected):
        raise ValueError("incomplete or duplicate raw search capture")
    target.mkdir(parents=True, exist_ok=False)
    _, fresh = kr.prepare(str(source), str(target))
    if dsn_body(Path(fresh), board) != dsn_body(original, board):
        raise ValueError("saved DSN does not match fresh native export")
    shutil.copyfile(original, target / f"{board}.dsn")
    for file in (report, index, handoff / f"{board}.ses", handoff / "input-manifest.json",
                 *(handoff / name for name in sorted(expected))):
        shutil.copyfile(file, target / file.name)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("source", "handoff", "target"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    reuse(args.source, args.handoff, args.target)
