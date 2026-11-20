# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""The one step of the IPC plugin that needs KiCad's `pcbnew` Python module: exporting the DSN.

KiCad 10's IPC API cannot export files, and the plugin's own interpreter (a virtual environment
KiCad makes for it) usually cannot import `pcbnew`. So the plugin runs this file with an
interpreter that can (see hr_core.python_candidates):

  python hr_bridge.py export BOARD.kicad_pcb OUT.dsn

It prints one JSON line: {"pour_nets": [...]}. Exit status 3 means this interpreter has no
`pcbnew`: the caller tries the next one. BOARD is a copy the plugin saved; it is not changed.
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


def main(argv, importer=__import__):
    if len(argv) != 3 or argv[0] != "export":
        print(__doc__, file=sys.stderr)
        return 64
    try:
        importer("pcbnew")
    except ImportError as e:
        print("no pcbnew in %s: %s" % (sys.executable, e), file=sys.stderr)
        return NO_PCBNEW
    tools = tools_path()
    if tools is None:
        print("kicad_roundtrip.py was not found next to the plugin", file=sys.stderr)
        return 1
    sys.path.insert(0, tools)
    import kicad_roundtrip as rt
    try:
        pour_nets = rt.export_for_routing(argv[1], argv[2], keep_pours=True)
    except SystemExit as e:  # kicad_roundtrip reports a failed export this way
        print("export failed: %s" % e, file=sys.stderr)
        return 1
    print(json.dumps({"pour_nets": pour_nets}))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
