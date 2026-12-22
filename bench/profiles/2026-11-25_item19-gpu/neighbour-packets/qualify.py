# SPDX-License-Identifier: AGPL-3.0-or-later
"""Import a suite of saved HyperRoute sessions into the exact stripped StudyPC boards."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import shutil
import sys
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "tools"))
import kicad_roundtrip as kicad
from ab_bench import session_hash


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest() if path.is_file() else None


def qualify(root, sessions, stem, name, meta, scratch):
    inputs = root / "ab" / "dsns"
    pcb = inputs / (name + ".kicad_pcb")
    dsn = digest(pcb.with_suffix(".dsn"))
    project = digest(pcb.with_suffix(".kicad_pro"))
    if dsn != meta["dsn_sha256"] or project != meta["project_sha256"]:
        raise ValueError(f"{name}: input or project rules changed")
    # DRC can write preferences beside the board. Work with an isolated, byte-identical copy.
    stripped = scratch / pcb.name
    shutil.copyfile(pcb, stripped)
    kicad.copy_project_rules(str(pcb), str(stripped))
    initial = kicad.copper_stats(str(stripped))
    if initial["tracks"] or initial["vias"]:
        raise ValueError(f"{name}: board contains existing track or via copper")
    trial = stem.format(board=name)
    ses = sessions / (trial + ".ses")
    report = json.loads((sessions / (trial + ".json")).read_text())
    routed = scratch / "routed.kicad_pcb"
    kicad.import_ses(str(stripped), str(ses), str(routed))
    before = kicad.drc(str(stripped))
    after = kicad.drc(str(routed))
    new = kicad.new_violations(after, before)
    score, off = kicad.scored(str(stripped), str(routed), False, False, report)
    return dict(board=name, suite=meta["suite"], dsn_sha256=dsn, project_sha256=project,
                stripped_sha256=digest(pcb), rules_sha256=digest(pcb.with_suffix(".kicad_dru")),
                session=session_hash(ses), baseline_errors=before["violations"],
                routed_errors=after["violations"], new_violations=len(new),
                new_types=dict(Counter(sig.split("|", 1)[0] for sig in new)), score=score,
                off_board=off, copper=kicad.copper_stats(str(routed)))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("capture", type=Path)
    parser.add_argument("sessions", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--stem", default="{board}")
    parser.add_argument("--boards", nargs="+", help="subset of the captured boards to import")
    args = parser.parse_args()
    manifest = json.loads((args.capture / "input-manifest.json").read_text(encoding="utf-8-sig"))
    result = dict(kicad=kicad._pcbnew().Version(), capture_revision=manifest["source_revision"],
                  sessions=args.sessions.name, stem=args.stem, rows=[])
    for name in args.boards or manifest["boards"]:
        meta = manifest["boards"][name]
        with TemporaryDirectory() as scratch:
            row = qualify(args.capture, args.sessions, args.stem, name, meta, Path(scratch))
        result["rows"].append(row)
        print(name, row["score"]["routed"], row["new_violations"], flush=True)
    args.output.write_text(json.dumps(result, indent=2) + "\n")


if __name__ == "__main__":
    main()
