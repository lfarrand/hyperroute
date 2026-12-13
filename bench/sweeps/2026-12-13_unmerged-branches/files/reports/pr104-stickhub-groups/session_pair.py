"""Make and verify the two StickHub session fixtures using the saved routes; no search."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

from replay import COPPER, make_board, native_drc

NET = re.compile(r"^      \(net ([^\n]+)\n.*?^      \)\n", re.MULTILINE | re.DOTALL)
OLD_BEND = "1525067 -995357  1529353 -999643  1534353 -999643"
NEW_BEND = "1525067 -995357  1525781 -995357  1530067 -999643  1534353 -999643"


def import_session(source, session, target):
    import pcbnew
    board = pcbnew.LoadBoard(str(source))
    assert pcbnew.ImportSpecctraSES(board, str(session))
    assert pcbnew.SaveBoard(str(target), board)


def canonical_copper(board):
    # KiCad 10.0.8 writes the same physical items in a different order with new UUIDs.
    blocks = COPPER.findall(board.read_text(encoding="utf-8"))
    assert blocks
    return sorted(re.sub(r'\n\t\t\(uuid "[^"]+"\)', "", block) for block in blocks)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("artifact", "project", "cli", "out"):
        parser.add_argument(arg, type=Path)
    a = parser.parse_args()
    base = (a.artifact / "base.ses").read_text(encoding="utf-8")
    head = (a.artifact / "head-5df8d9e.ses").read_text(encoding="utf-8")
    # Normalize only the two file names; the remaining bytes must match CI determinism.
    header = head.replace("head-5df8d9e.ses\n  (base_design head-5df8d9e.dsn)", "StickHub.ses\n  (base_design StickHub.dsn)")
    digest = hashlib.sha256(header.encode()).hexdigest()
    assert digest == "de454fd3344ce5189e228efa5ba26258d7a22607ffc5c113e91ae991568a211a"
    result = {"head_with_ci_filenames_sha256": digest}
    reference = {m[1]: m[0] for m in NET.finditer(base)}
    pair = {"/U1D+", "/U1D-"}
    negative = NET.sub(lambda m: reference[m[1]] if m[1] in pair else m[0], header)
    assert negative.count(OLD_BEND) == 1
    positive = negative.replace(OLD_BEND, NEW_BEND)
    archived = a.artifact / "head-5df8d9e.routed.kicad_pcb"
    for name, contents, native in (("protected-pair", negative, "U1Dp-old-pair-in-head"),
                                   ("protected-pair-shift-5V", positive, "U1Dp-pair-shift-5V-bend")):
        board = make_board(a.out, name + "-source", archived, a.project)
        board.write_text(COPPER.sub("", board.read_text(encoding="utf-8")), encoding="utf-8")
        session = board.parent / "StickHub.ses"
        session.write_bytes(contents.encode())
        imported = make_board(a.out, name + "-import", board, a.project)
        subprocess.run([sys.executable, __file__, "--import", str(board), str(session), str(imported)], check=True)
        observed = canonical_copper(imported)
        expected = canonical_copper(a.out / native / "StickHub.kicad_pcb")
        assert observed == expected, "SES import differs from native replay"
        drc = native_drc(a.cli, imported)
        violations = Counter(v["type"] for v in drc["violations"])
        opens = drc["unconnected_items"]
        assert len(opens) == 4
        errors = [v for v in drc["violations"] if v["severity"] == "error"]
        if name == "protected-pair":
            # Either or both +5V segments meeting at the corner may be named on reimport.
            assert errors and all(v["type"] == "clearance" and "actual 0.1323 mm" in v["description"]
                                  and any("Via [/U1D-]" in i["description"] for i in v["items"])
                                  and any("Track [+5V]" in i["description"] for i in v["items"])
                                  for v in errors)
        else:
            assert not errors
        result[name] = dict(session_sha256=hashlib.sha256(session.read_bytes()).hexdigest(),
                            copper_items=len(observed), same_native_copper=True,
                            violations=dict(violations), errors=errors, native_routed=226-len(opens),
                            open_pairs=[[i["description"] for i in r["items"]] for r in opens])
    (a.out / "sessions.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    if len(sys.argv) == 5 and sys.argv[1] == "--import":
        import_session(*map(Path, sys.argv[2:]))
    else:
        main()
