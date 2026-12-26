# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Export the editor copy or prepare preview copies for KiCad DRC.

  python hr_bridge.py export BOARD.kicad_pcb OUT.dsn
  python hr_bridge.py preview BOARD.kicad_pcb CHANGES.json OUT_DIR --out-json OUT.json [--kicad-cli PATH]

The round-trip tools select native board I/O when pcbnew is absent or KR_NO_SWIG=1.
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


def main(argv):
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
    if cmd == "export":
        if rt.no_swig_requested() is False:
            try:
                rt._pcbnew()
            except ImportError as e:
                print("no pcbnew in %s: %s" % (sys.executable, e), file=sys.stderr)
                return NO_PCBNEW
        try:
            pour_nets = rt.export_for_routing(argv[1], argv[2], keep_pours=True)
        except (OSError, ValueError, RuntimeError, SystemExit) as e:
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
