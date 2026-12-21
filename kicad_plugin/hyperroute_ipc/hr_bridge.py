# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Export the DSN or prepare route-preview copies with refilled zones and DRC.

Set KR_NO_SWIG=1 to export a supported board without pcbnew. Preview needs pcbnew.

KiCad 10's IPC API cannot export files, and the plugin's own interpreter (a virtual environment
KiCad makes for it) usually cannot import `pcbnew`. So the plugin runs this file with an
interpreter that can (see hr_core.python_candidates):

  python hr_bridge.py export BOARD.kicad_pcb OUT.dsn
  python hr_bridge.py preview BOARD.kicad_pcb CHANGES.json OUT_DIR --out-json OUT.json [--kicad-cli PATH]

`export` prints one JSON line: {"pour_nets": [...]}. `preview` writes the comparison artifacts
JSON to OUT.json and prints {"ok": true, "out_json": "..."}. Exit status 3 means this interpreter
has no `pcbnew`: the caller tries the next one. BOARD is a copy the plugin saved; it is not changed.
"""
import json
import os
import sys

HERE = os.path.dirname(os.path.realpath(__file__))
NO_PCBNEW = 3


def tools_path(here=HERE):
    """The folder holding kicad_roundtrip.py: this one in a release zip, tools/ in a checkout."""
    for cand in (here, os.path.join(here, "..", "..", "tools")):
        if os.path.exists(os.path.join(cand, "kicad_roundtrip.py")):
            return os.path.abspath(cand)
    return None


def _parse_preview_args(argv):
    if len(argv) < 4:
        return None
    board_path, changes_path, outdir = argv[1], argv[2], argv[3]
    out_json = os.path.join(outdir, "artifacts.json")
    kicad_cli = None
    i = 4
    while i < len(argv):
        if argv[i] == "--out-json" and i + 1 < len(argv):
            out_json = argv[i + 1]
            i += 2
        elif argv[i] == "--kicad-cli" and i + 1 < len(argv):
            kicad_cli = argv[i + 1]
            i += 2
        else:
            return None
    return board_path, changes_path, outdir, out_json, kicad_cli


def main(argv, importer=__import__):
    if not argv or argv[0] not in ("export", "preview"):
        print(__doc__, file=sys.stderr)
        return 64
    cmd = argv[0]
    if cmd == "export" and len(argv) != 3:
        print(__doc__, file=sys.stderr)
        return 64
    preview_args = None
    if cmd == "preview":
        preview_args = _parse_preview_args(argv)
        if preview_args is None:
            print(__doc__, file=sys.stderr)
            return 64
    tools = tools_path()
    if tools is None:
        print("kicad_roundtrip.py was not found next to the plugin", file=sys.stderr)
        return 1
    if tools not in sys.path:
        sys.path.insert(0, tools)
    import kicad_roundtrip as rt
    if rt.no_swig_requested():
        if cmd == "preview":
            print("Route preview requires pcbnew to refill the comparison copies.", file=sys.stderr)
            return 1
    else:
        try:
            importer("pcbnew")
        except ImportError as e:
            print("no pcbnew in %s: %s" % (sys.executable, e), file=sys.stderr)
            return NO_PCBNEW
    if cmd == "export":
        try:
            pour_nets = rt.export_for_routing(argv[1], argv[2], keep_pours=True)
        except (SystemExit, ValueError) as e:
            print("export failed: %s" % e, file=sys.stderr)
            return 1
        print(json.dumps({"pour_nets": pour_nets}))
        return 0

    board_path, changes_path, outdir, out_json, kicad_cli = preview_args
    if HERE not in sys.path:
        sys.path.insert(0, HERE)
    import route_preview
    try:
        with open(changes_path, encoding="utf-8") as f:
            changes = json.load(f)
        artifacts = route_preview.prepare_kicad_preview_artifacts(
            board_path,
            outdir,
            changes=changes,
            kicad_cli=kicad_cli,
            refill_zones=True,
        )
        os.makedirs(os.path.dirname(os.path.abspath(out_json)), exist_ok=True)
        with open(out_json, "w", encoding="utf-8") as f:
            json.dump(artifacts, f)
    except (OSError, ValueError, RuntimeError, SystemExit) as e:
        print("preview failed: %s" % e, file=sys.stderr)
        return 1
    print(json.dumps({"ok": True, "out_json": out_json}))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
